#pragma once

#include "geometry/section/math.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace geometry::section
{
    /** @brief Stresses or strains, in this order: xx, yy, zz, xy, yz, zx. */
    using Tensor = std::array<double, 6>;

    /** @brief Von Mises' stress: what makes a material yield, whatever its direction. */
    [[nodiscard]] double vonMises(const Tensor& stress);

    /** @brief Stresses for strains, over the Young's modulus of solid plastic. Shears are changes of angle, twice those of the tensor. */
    using Elasticity = std::array<std::array<double, 6>, 6>;

    /** @brief How what is made in layers gives: the same all around the way it goes up. */
    struct LayeredStiffness
    {
        double aside   = 0.0; // pulled sideways, and kept from narrowing: what that takes,
        double across  = 0.0; // and what keeps it from narrowing, sideways
        double between = 0.0; // and from one layer to the next
        double up      = 0.0; // pulled that way, likewise
        double slide   = 0.0; // layers over one another

        /** @brief That of what gives the same way in every direction. */
        [[nodiscard]] static constexpr LayeredStiffness even(double stiffness, double poisson) noexcept
        {
            const double scale = stiffness / ((1.0 + poisson) * (1.0 - 2.0 * poisson));
            return {.aside = scale * (1.0 - poisson), .across = scale * poisson, .between = scale * poisson, .up = scale * (1.0 - poisson), .slide = scale * (0.5 - poisson)};
        }

        /** @brief How stiff it is on the whole, over solid plastic. */
        [[nodiscard]] double share(double poisson) const noexcept;

        /** @brief Young's modulus upright, over solid plastic's: free to narrow. */
        [[nodiscard]] double pulledUp() const noexcept;

        /** @brief Young's modulus sideways, likewise. */
        [[nodiscard]] double pulledAside() const noexcept;

        /** @param way The one it goes up, a unit vector. */
        [[nodiscard]] Elasticity elasticity(const Vec3& way) const;

        friend bool operator==(const LayeredStiffness&, const LayeredStiffness&) = default;
    };

    /** @brief Which corner of a cube: one bit for each axis. */
    [[nodiscard]] constexpr std::array<std::int32_t, 3> cornerOf(std::size_t corner)
    {
        return {static_cast<std::int32_t>(corner & 1U), static_cast<std::int32_t>((corner >> 1U) & 1U), static_cast<std::int32_t>((corner >> 2U) & 1U)};
    }

    /**
     * @brief The equations of a cube of side 1 and stiffness 1, part of which
     * is solid plastic, and part the sparse inside of a print: what its
     * corners do when they move. For others, forces go up as both, and
     * stresses as the second over the first.
     *
     * Eight nodes, and the extra modes that let it bend (Wilson's). They are
     * worked out on what is solid only, third by third along each axis, so a
     * surface can go through the cube any way it likes (the finite cell
     * method). The modes pull nothing on average, so that an even pull gives an
     * even stress (Taylor's correction).
     */
    class CubeElement
    {
      public:
        static constexpr std::size_t kMoves  = 24; // of its eight corners, along each axis
        static constexpr std::size_t kThirds = 27;

        using Moves   = std::array<double, kMoves>;           // or forces
        using Matrix  = std::array<float, 324>;               // forces for moves: a block for each two corners, the first no greater (see blockOf())
        using Fill    = std::array<float, kThirds>;           // how full each third is, [0, 1]: x goes fastest, then y
        using Springs = std::array<std::array<double, 8>, 8>; // forces on corners for moves of corners, the same along each axis

        /** @brief How full each eighth of a third is: by which corner of it, as cornerOf() tells. */
        using Eighths = std::array<float, 8>;

        /** @brief What is in each third. */
        struct Content
        {
            std::array<Eighths, kThirds> plastic{}; // solid
            std::array<Eighths, kThirds> core{};    // the sparse inside
        };

        /** @param core How the sparse inside gives, if there is any. */
        explicit CubeElement(double poisson, const std::optional<Elasticity>& core = {});

        [[nodiscard]] Matrix matrixOf(const Content& content) const;

        /** @brief Where in a matrix the forces on corner a for moves of corner b are, row after row; a is no greater than b. */
        [[nodiscard]] static constexpr std::size_t blockOf(std::size_t a, std::size_t b) noexcept
        {
            return 9 * (a * (15 - a) / 2 + b);
        }

        /** @brief Springs that hold thirds of it in place, as much as they are full. */
        [[nodiscard]] static Springs hold(const Fill& thirds, double stiffness);

        /** @brief Adds some that hold a third by the end of what fills it, that way: a unit vector. */
        static void holdEnd(Springs& springs, std::size_t third, float full, const Vec3& way, double stiffness);

        /** @brief How much each corner counts at a point of it, from 0 to 1 along each axis. */
        [[nodiscard]] static std::array<double, 8> sharesAt(const Vec3& p);

        /** @brief The stress in the middle of each third when its corners move: that of solid plastic, which the inside is as strained as. */
        [[nodiscard]] std::array<Tensor, kThirds> stressesIn(const Content& content, const Moves& moves) const;

        /**
         * @brief How hard the plastic of the inside works, over solid plastic
         * strained as much: as the energy it stores tells, on the whole.
         *
         * @param stress That of solid plastic.
         * @param plastic The share of the inside that is.
         */
        [[nodiscard]] double effortOfCore(const Tensor& stress, double plastic) const;

        /** @brief The middle of a third, from 0 to 1 along each axis. */
        [[nodiscard]] static Vec3 middleOf(std::size_t third);

        /**
         * @brief The forces on all corners. Moving or turning the cube as a
         * whole gives none, to double precision: long thin walls would bend by
         * rounding else.
         */
        [[nodiscard]] static Moves forcesFor(const Matrix& matrix, const Moves& moves);

        /** @brief Adds the forces on all corners, but for rounding. */
        static void addForces(const Matrix& matrix, const std::array<float, kMoves>& moves, std::array<float, kMoves>& forces);

        /** @brief Adds those of springs. */
        template <typename Number>
        static void addSprings(const Springs& springs, const std::array<Number, kMoves>& moves, std::array<Number, kMoves>& forces)
        {
            for (std::size_t a = 0; a < 8; ++a)
                for (std::size_t b = 0; b < 8; ++b)
                    for (std::size_t axis = 0; axis < 3; ++axis)
                        forces[3 * a + axis] += static_cast<Number>(springs[a][b]) * moves[3 * b + axis];
        }

        /** @brief Adds to a cube twice as wide what one of the eight in it does, and what holds it, if anything does, when it moves along. */
        static void addAsPart(Matrix& whole, const Matrix& part, const Springs* springs, std::size_t corner);

      private:
        static constexpr std::size_t kModes  = 9; // that bend it: three along each axis
        static constexpr std::size_t kAll    = kMoves + kModes;
        static constexpr std::size_t kTensor = 6;

        using Strains = std::array<std::array<double, kAll>, kTensor>; // for moves and modes; or stresses
        using System  = std::array<std::array<double, kAll>, kAll>;
        using Half    = std::array<float, kAll*(kAll + 1) / 2>; // of one, which is symmetric: row after row, from the diagonal on

        // How modes follow the corners, and their mean strains over what is solid.
        struct Settled
        {
            System  system{};
            Strains mean{}; // strains, for modes only
        };

        // Of one thing a third can be made of.
        struct Part
        {
            // On its own, a piece of the cube.
            struct Piece
            {
                Half                                         system{};
                std::array<std::array<float, kAll>, kTensor> stresses{}; // over it
            };

            Elasticity         elastic{};
            std::vector<Piece> thirds;
            std::vector<Piece> eighths; // of thirds, third after third
        };

        struct Sums;

        [[nodiscard]] static Strains strainsAt(const Vec3& p);
        [[nodiscard]] static Strains stressesFor(const Elasticity& elastic, const Strains& strains);
        [[nodiscard]] static Part    partOf(const Elasticity& elastic);
        static void                  add(Sums& sums, const Part& part, std::size_t third, const Eighths& shares);
        [[nodiscard]] Settled        settle(const Content& content) const;
        // Takes out of the modes what they pull on average: then they bend the cube, and no more.
        static void          takePullsOut(Settled& settled, const Strains& pulls, const Elasticity& elastic);
        static void          leaveNoForceOnModes(System& all);
        [[nodiscard]] Tensor stressAt(std::size_t third, const Settled& settled, const Moves& moves, const std::array<double, kModes>& bent) const;

        double               poisson_;
        Part                 plastic_;
        std::optional<Part>  core_;
        std::vector<Strains> middles_; // in the middle of each third
    };
} // namespace geometry::section
