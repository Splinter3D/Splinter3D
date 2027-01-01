#include "geometry/section/triangle_pair.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace geometry::section
{
    namespace
    {
        constexpr double kInfinity = std::numeric_limits<double>::infinity();
        constexpr double kNowhere  = std::numeric_limits<double>::quiet_NaN();

        // Whether a coordinate of A is under one of B.
        bool isUnder(double a, double b, double push) noexcept
        {
            return a == b ? push < 0.0 : a < b;
        }

        // From a to b, or from b to a: rounding must not lead out of what boxes say a triangle takes up.
        double within(double value, double a, double b) noexcept
        {
            return std::clamp(value, std::min(a, b), std::max(a, b));
        }

        // y and z at x on a segment, exact at its ends.
        struct YZ
        {
            double y = kNowhere;
            double z = kNowhere;
        };

        YZ onSegment(const Vec3& from, const Vec3& to, double x) noexcept
        {
            const double left   = x - from.x;
            const double right  = x - to.x;
            const bool   isLeft = std::abs(left) < std::abs(right);
            const double share  = (isLeft ? left : right) / (to.x - from.x);
            if (!std::isfinite(share))
                return {from.y, from.z};
            const Vec3& start = isLeft ? from : to;
            return {within(start.y + share * (to.y - from.y), from.y, to.y), within(start.z + share * (to.z - from.z), from.z, to.z)};
        }

        // An edge over or under a corner, seen along Y. There is a point of it at the corner's x if at.y is a number.
        struct Shadow
        {
            int sign = 0;
            YZ  at;

            [[nodiscard]] bool isThere() const noexcept
            {
                return std::isfinite(at.y);
            }
        };

        // A corner of A before an edge of B.
        Shadow shadowOf(const Corner& a, const Vec3& from, const Vec3& to) noexcept
        {
            Shadow shadow;
            shadow.sign = static_cast<int>(isUnder(a.at.x, to.x, a.out.x)) - static_cast<int>(isUnder(a.at.x, from.x, a.out.x));
            if (shadow.sign == 0)
                return shadow;
            shadow.at = onSegment(from, to, a.at.x);
            if (!isUnder(a.at.y, shadow.at.y, a.out.y))
                shadow.sign = 0;
            return shadow;
        }

        // Of the two ends of an edge of A, the way the one nearest to a point goes.
        const Vec3& outNear(const Corner& from, const Corner& to, const Vec3& p) noexcept
        {
            const Vec3 a = from.at - p;
            const Vec3 b = to.at - p;
            return dot(a, a) < dot(b, b) ? from.out : to.out;
        }

        // An edge of A before a corner of B.
        Shadow shadowOf(const Corner& from, const Corner& to, const Vec3& b) noexcept
        {
            Shadow shadow;
            shadow.sign = static_cast<int>(isUnder(from.at.x, b.x, from.out.x)) - static_cast<int>(isUnder(to.at.x, b.x, to.out.x));
            if (shadow.sign == 0)
                return shadow;
            shadow.at = onSegment(from.at, to.at, b.x);
            if (!isUnder(shadow.at.y, b.y, outNear(from, to, b).y))
                shadow.sign = 0;
            return shadow;
        }

        // Where two segments cross, given two points of each with the same x, one on each side: x, their y, and z on each.
        struct Meeting
        {
            double x = kNowhere;
            double y = kNowhere;
            double a = kNowhere;
            double b = kNowhere;
        };

        Meeting meetingOf(const Vec3& aLeft, const Vec3& aRight, const Vec3& bLeft, const Vec3& bRight) noexcept
        {
            const double left   = bLeft.y - aLeft.y;
            const double right  = bRight.y - aRight.y;
            const bool   isLeft = std::abs(left) < std::abs(right);
            double       share  = (isLeft ? left : right) / (left - right);
            if (!std::isfinite(share))
                share = 0.0;
            const Vec3&  a     = isLeft ? aLeft : aRight;
            const Vec3&  b     = isLeft ? bLeft : bRight;
            const double aRise = aRight.y - aLeft.y;
            const double bRise = bRight.y - bLeft.y;
            const bool   useA  = std::abs(aRise) < std::abs(bRise); // the flattest tells y best
            return {a.x + share * (aRight.x - aLeft.x), (useA ? a.y : b.y) + share * (useA ? aRise : bRise),
                    within(a.z + share * (aRight.z - aLeft.z), aLeft.z, aRight.z), within(b.z + share * (bRight.z - bLeft.z), bLeft.z, bRight.z)};
        }

        // Gathers the two points around what is looked for: one in the shadow, the other not.
        template <typename Point>
        struct Sides
        {
            std::array<Point, 2> points{};
            std::size_t          count  = 0;
            bool                 isDark = false;

            void add(bool dark, const Point& point) noexcept
            {
                if (count < 2 && (count == 0 || dark != isDark))
                {
                    isDark          = dark;
                    points[count++] = point;
                }
            }
        };

        // Two edges that cross seen from above, A's under B's.
        struct Crossing
        {
            int     sign = 0;
            Meeting at;

            [[nodiscard]] bool isThere() const noexcept
            {
                return std::isfinite(at.x);
            }
        };

        // The shadows are those of the corners of each edge and the other edge, in the order of the corners.
        Crossing crossingOf(const Corner& aFrom, const Corner& aTo, const Vec3& bFrom, const Vec3& bTo, const std::array<Shadow, 2>& ofA,
                            const std::array<Shadow, 2>& ofB) noexcept
        {
            struct Both
            {
                Vec3 a;
                Vec3 b;
            };

            Crossing    crossing;
            Sides<Both> sides;
            for (const bool isEnd : {false, true})
                if (const Shadow& s = ofA[isEnd ? 1 : 0]; s.isThere())
                {
                    const Vec3& p = isEnd ? aTo.at : aFrom.at;
                    crossing.sign += isEnd ? s.sign : -s.sign;
                    sides.add(s.sign != 0, {p, {p.x, s.at.y, s.at.z}});
                }
            for (const bool isEnd : {false, true})
                if (const Shadow& s = ofB[isEnd ? 1 : 0]; s.isThere())
                {
                    const Vec3& p = isEnd ? bTo : bFrom;
                    crossing.sign += isEnd ? s.sign : -s.sign;
                    sides.add(s.sign != 0, {{p.x, s.at.y, s.at.z}, p});
                }
            if (crossing.sign == 0)
                return crossing;
            crossing.at = meetingOf(sides.points[0].a, sides.points[1].a, sides.points[0].b, sides.points[1].b);
            if (!isUnder(crossing.at.a, crossing.at.b, outNear(aFrom, aTo, {crossing.at.x, crossing.at.y, crossing.at.a}).z))
                crossing.sign = 0;
            return crossing;
        }

        // A triangle over a corner of A, or under a corner of B: 1 if the corner enters its solid on the way, -1 if it leaves it.
        struct Cover
        {
            int    sign = 0;
            double z    = kNowhere;

            [[nodiscard]] bool isThere() const noexcept
            {
                return std::isfinite(z);
            }
        };

        // forward[i]: whether edge i of the triangle goes the way its shadow was asked for.
        Cover coverOf(const std::array<Shadow, 3>& shadows, const std::array<bool, 3>& forward, bool isOverA, double y) noexcept
        {
            Cover     cover;
            Sides<YZ> sides;
            for (std::size_t i = 0; i < 3; ++i)
                if (shadows[i].isThere())
                {
                    cover.sign += forward[i] == isOverA ? -shadows[i].sign : shadows[i].sign;
                    sides.add(shadows[i].sign != 0, shadows[i].at);
                }
            if (cover.sign != 0)
            {
                const auto& [first, second] = sides.points;
                cover.z                     = onSegment({first.y, first.z, 0.0}, {second.y, second.z, 0.0}, y).y;
            }
            return cover;
        }

        Cover over(const Corner& a, const std::array<Shadow, 3>& shadows, const std::array<bool, 3>& forward) noexcept
        {
            Cover cover = coverOf(shadows, forward, true, a.at.y);
            if (cover.sign != 0 && !isUnder(a.at.z, cover.z, a.out.z))
                cover.sign = 0;
            return cover;
        }

        Cover under(const Vec3& b, const std::array<Corner, 3>& triangle, const std::array<Shadow, 3>& shadows, const std::array<bool, 3>& forward) noexcept
        {
            Cover cover = coverOf(shadows, forward, false, b.y);
            if (cover.sign == 0)
                return cover;
            const Corner* nearest = nullptr;
            double        least   = kInfinity;
            for (const Corner& corner : triangle)
            {
                const Vec3   away     = b - corner.at;
                const double distance = dot(away, away);
                if (nearest == nullptr || distance < least)
                {
                    nearest = &corner;
                    least   = distance;
                }
            }
            if (!isUnder(cover.z, b.z, nearest->out.z))
                cover.sign = 0;
            return cover;
        }

        // Points of an edge, and under or over them, of the triangle.
        struct Level
        {
            Vec3 edge; // y and z swapped: meetingOf() looks for equal y
            Vec3 triangle;
        };

        Vec3 pointOf(const Sides<Level>& sides) noexcept
        {
            const auto&   p  = sides.points;
            const Meeting at = meetingOf(p[0].edge, p[1].edge, p[0].triangle, p[1].triangle);
            return {at.x, at.a, at.y};
        }

        // What an edge has over or under it of a triangle: whether it goes through it, and where.
        class Meetings
        {
          public:
            // One of its ends; `sign`: that of the cover, as the edge goes.
            void addCorner(const Vec3& p, const Cover& cover, int sign) noexcept
            {
                if (!cover.isThere())
                    return;
                sign_ += sign;
                sides_.add(cover.sign != 0, {{p.x, p.z, p.y}, {p.x, cover.z, p.y}});
            }

            // One of the triangle's edges, and how high it and this one are there.
            void addCrossing(const Crossing& c, double here, double other, bool isForward) noexcept
            {
                sign_ -= isForward ? c.sign : -c.sign;
                sides_.add(c.sign != 0, {{c.at.x, here, c.at.y}, {c.at.x, other, c.at.y}});
            }

            [[nodiscard]] Piercing piercing() const noexcept
            {
                return sign_ != 0 ? Piercing{sign_, pointOf(sides_)} : Piercing{};
            }

          private:
            Sides<Level> sides_;
            int          sign_ = 0;
        };

        std::array<bool, 3> forwardOf(const std::array<Way, 3>& ways) noexcept
        {
            return {ways[0].isForward, ways[1].isForward, ways[2].isForward};
        }

        // A corner of A and the edges of a triangle of B.
        std::array<Shadow, 3> shadowsOf(const Corner& a, const std::array<Vec3, 3>& b, const std::array<Way, 3>& waysB) noexcept
        {
            return {shadowOf(a, b[waysB[0].from], b[waysB[0].to]), shadowOf(a, b[waysB[1].from], b[waysB[1].to]), shadowOf(a, b[waysB[2].from], b[waysB[2].to])};
        }

        // The edges of a triangle of A and a corner of B.
        std::array<Shadow, 3> shadowsOf(const std::array<Corner, 3>& a, const std::array<Way, 3>& waysA, const Vec3& b) noexcept
        {
            return {shadowOf(a[waysA[0].from], a[waysA[0].to], b), shadowOf(a[waysA[1].from], a[waysA[1].to], b), shadowOf(a[waysA[2].from], a[waysA[2].to], b)};
        }

        // Which corners of two triangles are over or under the other one, and where their edges cross, seen from above.
        struct Overlap
        {
            std::array<Cover, 3>                   overA; // by corner
            std::array<Cover, 3>                   underB;
            std::array<std::array<Crossing, 3>, 3> crossings; // [edge of A][edge of B]

            Overlap(const std::array<Corner, 3>& a, const std::array<Way, 3>& waysA, const std::array<Vec3, 3>& b, const std::array<Way, 3>& waysB) noexcept
            {
                std::array<std::array<Shadow, 3>, 3> cornersOfA; // [corner of A][edge of B]
                std::array<std::array<Shadow, 3>, 3> cornersOfB; // [corner of B][edge of A]
                for (std::size_t corner = 0; corner < 3; ++corner)
                {
                    cornersOfA[corner] = shadowsOf(a[corner], b, waysB);
                    cornersOfB[corner] = shadowsOf(a, waysA, b[corner]);
                }
                for (std::size_t corner = 0; corner < 3; ++corner)
                {
                    overA[corner]  = over(a[corner], cornersOfA[corner], forwardOf(waysB));
                    underB[corner] = under(b[corner], a, cornersOfB[corner], forwardOf(waysA));
                }
                for (std::size_t i = 0; i < 3; ++i)
                    for (std::size_t j = 0; j < 3; ++j)
                        crossings[i][j] = crossingOf(a[waysA[i].from], a[waysA[i].to], b[waysB[j].from], b[waysB[j].to],
                                                     {cornersOfA[waysA[i].from][j], cornersOfA[waysA[i].to][j]},
                                                     {cornersOfB[waysB[j].from][i], cornersOfB[waysB[j].to][i]});
            }
        };
    } // namespace

    std::array<Way, 3> waysOf(const Triangle& t) noexcept
    {
        std::array<Way, 3> ways{};
        for (std::size_t i = 0; i < 3; ++i)
        {
            const std::size_t j = (i + 1) % 3;
            ways[i]             = t.v[i] < t.v[j] ? Way{i, j, true} : Way{j, i, false};
        }
        return ways;
    }

    TrianglePair::TrianglePair(const std::array<Corner, 3>& a, const std::array<Way, 3>& waysA, const std::array<Vec3, 3>& b,
                               const std::array<Way, 3>& waysB) noexcept
    {
        const auto [overA, underB, crossings] = Overlap(a, waysA, b, waysB);
        for (std::size_t edge = 0; edge < 3; ++edge)
        {
            const Way& way = waysA[edge];
            Meetings   found;
            found.addCorner(a[way.from].at, overA[way.from], overA[way.from].sign);
            found.addCorner(a[way.to].at, overA[way.to], -overA[way.to].sign);
            for (std::size_t other = 0; other < 3; ++other)
                if (const Crossing& c = crossings[edge][other]; c.isThere())
                    found.addCrossing(c, c.at.a, c.at.b, waysB[other].isForward);
            ofA[edge] = found.piercing();
            any       = any || ofA[edge].sign != 0;
        }
        for (std::size_t edge = 0; edge < 3; ++edge)
        {
            const Way& way = waysB[edge];
            Meetings   found;
            found.addCorner(b[way.from], underB[way.from], -underB[way.from].sign);
            found.addCorner(b[way.to], underB[way.to], underB[way.to].sign);
            for (std::size_t other = 0; other < 3; ++other)
                if (const Crossing& c = crossings[other][edge]; c.isThere())
                    found.addCrossing(c, c.at.b, c.at.a, waysA[other].isForward);
            ofB[edge] = found.piercing();
            any       = any || ofB[edge].sign != 0;
        }
    }

    int insideUnder(const Corner& a, const std::array<Vec3, 3>& b, const std::array<Way, 3>& waysB) noexcept
    {
        return over(a, shadowsOf(a, b, waysB), forwardOf(waysB)).sign;
    }

    int insideOver(const Vec3& b, const std::array<Corner, 3>& a, const std::array<Way, 3>& waysA) noexcept
    {
        return -under(b, a, shadowsOf(a, waysA, b), forwardOf(waysA)).sign;
    }
} // namespace geometry::section
