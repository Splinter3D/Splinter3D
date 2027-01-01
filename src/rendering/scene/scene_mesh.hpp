#pragma once

#include "geometry/section/math.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

/**
 * @file scene_mesh.hpp
 * @brief The shapes a room and what stands in it are built from.
 */

namespace rendering::scene
{
    using geometry::section::Box3;
    using geometry::section::Vec2;
    using geometry::section::Vec3;

    /** @brief How a surface looks close up: drawn by the shader, from where it is, without any picture. */
    enum class Finish : std::uint8_t
    {
        Plain,
        Wood,     ///< planks along X
        Concrete, ///< the floor: polished, with joints
        Plaster,
        Plate, ///< a print plate: grained, with a grid in cm
        Metal,
        Light,          ///< gives light: its colour is how bright it is
        Sky,            ///< what is seen through a window
        Pegboard,       ///< with holes every 25.4 mm
        Strands,        ///< filament around a spool, or the layers of a print
        StrandsAroundX, ///< those of what lies on its side: Builder sees to it
        Ruler,          ///< steel, with marks every mm along its own X
    };

    struct Material
    {
        Vec3   colour{0.5, 0.5, 0.5}; ///< linear: how much light comes back
        Finish finish = Finish::Plain;
        double gloss  = 0.2; ///< from 0, chalk, to 1, a mirror
    };

    /** @brief What the graphics card gets for each corner. */
    struct Vertex
    {
        std::array<float, 3>        position{};
        std::array<float, 3>        normal{};
        std::array<float, 4>        material{}; ///< the colour; the finish, plus the gloss as a fraction (see packFinish())
        std::array<std::uint8_t, 4> light{};    ///< what shines on it (see packLight()); how much of the sun gets there
    };

    /** @brief A finish and a gloss as one number: the shader takes its whole part, and what is left. */
    [[nodiscard]] constexpr float packFinish(Finish finish, double gloss) noexcept
    {
        return static_cast<float>(static_cast<double>(finish) + 0.1 + 0.8 * gloss);
    }

    /** @brief The brightest light a corner can hold: what the shader multiplies by. */
    inline constexpr double kBrightest = 6.0;

    /** @brief Light as a byte, finer in the dark, as eyes are: the square root of its share of kBrightest. */
    [[nodiscard]] std::uint8_t packLight(double light) noexcept;

    /** @brief What stops light: a box or a cylinder, turned any way. Simpler than what is drawn. */
    struct Solid
    {
        Vec3                center;
        std::array<Vec3, 3> axes{Vec3{1.0, 0.0, 0.0}, Vec3{0.0, 1.0, 0.0}, Vec3{0.0, 0.0, 1.0}};
        Vec3                half;            ///< along each axis; for a cylinder, its radius twice, then half its height
        bool                isRound = false; ///< around its third axis
        Vec3                colour;

        [[nodiscard]] Box3 box() const;
        /** @brief Whether a point is in it, by more than `margin`. */
        [[nodiscard]] bool contains(const Vec3& point, double margin) const;
        /** @brief Whether a ray enters it before `reach`, and where: a ray that starts inside does not. */
        [[nodiscard]] bool isEntered(const Vec3& from, const Vec3& along, double& reach) const;
    };

    /** @brief When something is not drawn, so that the models stay in sight. */
    enum class Role : std::uint8_t
    {
        Shell,     ///< walls, floor and ceiling: only seen from the inside
        Support,   ///< what the models stand on: gone when looked at from below
        Furniture, ///< gone when it is between the user and the models, or against a wall seen from behind
        OnDesk,    ///< as furniture, and gone when the desk is
    };

    /** @brief What is drawn, or not, together. */
    struct Piece
    {
        Role                       role = Role::Furniture;
        std::vector<Vertex>        vertices;
        std::vector<std::uint32_t> triangles; ///< three corners each, seen from the side they turn left on
        std::vector<std::uint32_t> solids;    ///< by corner: which solid it is part of (kNoSolid: none)
        Box3                       box;
    };

    inline constexpr std::uint32_t kNoSolid = ~std::uint32_t{0};

    /**
     * @brief Adds shapes to a piece, in a frame of its own: at() gives one
     * moved and turned, for what stands on something else.
     */
    class Builder
    {
      public:
        Builder(Piece& piece, std::vector<Solid>& solids)
            : piece_(&piece)
            , solids_(&solids)
        { }

        /** @brief Around a point of this one, turned around Z, then tilted around its own X, in degrees. */
        [[nodiscard]] Builder at(const Vec3& origin, double yaw = 0.0, double tilt = 0.0) const;

        /**
         * @brief A box standing on `base` (the middle of its underside), its
         * edges rounded by `edge` mm. `cell`: how far apart light is worked
         * out on it; 0 for only at its corners.
         */
        void box(const Vec3& base, const Vec3& size, const Material& material, double edge = 1.5, double cell = 0.0) const;

        /** @brief A cylinder standing on `base`. */
        void cylinder(const Vec3& base, double radius, double height, const Material& material, double edge = 1.0, int sides = 24) const;

        /** @brief Turned around Z: a profile (how far from the axis, how high) from its foot up; its corners stay sharp where it bends by more than 40 degrees. */
        void lathe(const Vec3& base, std::span<const Vec2> profile, const Material& material, int sides = 28) const;

        /** @brief An outline, turning left, lying on XY at `base` and that thick. */
        void plate(const Vec3& base, std::span<const Vec2> outline, double thickness, const Material& material) const;

        /** @brief A round bar along a path. Does not stop light: for what is thin. */
        void bar(std::span<const Vec3> path, double radius, const Material& material, int sides = 8) const;

        /** @brief A flat surface, only seen from where u turns left to v, with light worked out every `cell` mm. */
        void sheet(const Vec3& corner, const Vec3& u, const Vec3& v, const Material& material, double cell) const;

        /** @brief Where one of its points is in the room. */
        [[nodiscard]] Vec3 place(const Vec3& point) const;

      private:
        [[nodiscard]] Vec3 turn(const Vec3& direction) const;
        std::uint32_t      vertex(const Vec3& position, const Vec3& normal, const Material& material, std::uint32_t solid) const;
        void               triangle(std::uint32_t a, std::uint32_t b, std::uint32_t c) const;
        void               quad(std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d) const;
        std::uint32_t      addSolid(const Vec3& center, const Vec3& half, bool isRound, const Vec3& colour) const;

        // What a surface is like, and which solid it is part of.
        struct Skin
        {
            const Material* material = nullptr;
            std::uint32_t   solid    = kNoSolid;
        };

        // A grid of corners over origin + u + v, all facing where u turns left to v.
        void grid(const Vec3& origin, const Vec3& u, const Vec3& v, std::array<std::size_t, 2> cells, const Skin& skin) const;

        // A box with rounded edges, as its faces, edges and corners are made.
        struct RoundedBox
        {
            Vec3                       center;
            Vec3                       half;
            Vec3                       inner; // without the rounding
            double                     bevel = 0.0;
            std::array<std::size_t, 3> cells{1, 1, 1}; // along each axis
            Skin                       skin;
        };

        void addFaces(const RoundedBox& shape) const;
        // The rounding between two faces, along an axis.
        void addEdge(const RoundedBox& shape, std::size_t along, bool isHighA, bool isHighB) const;
        void addCorners(const RoundedBox& shape) const;

        Piece*              piece_;
        std::vector<Solid>* solids_;
        Vec3                origin_;
        std::array<Vec3, 3> axes_{Vec3{1.0, 0.0, 0.0}, Vec3{0.0, 1.0, 0.0}, Vec3{0.0, 0.0, 1.0}};
    };

    /** @brief A path through the same points, bent instead of broken. */
    [[nodiscard]] std::vector<Vec3> rounded(std::span<const Vec3> path);
} // namespace rendering::scene
