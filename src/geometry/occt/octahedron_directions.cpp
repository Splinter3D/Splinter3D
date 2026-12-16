#include <array>
#include <cstddef>
#include <geometry/occt/octahedron_directions.hpp>
#include <map>
#include <utility>

namespace geometry::occt
{
    namespace
    {
        gp_Dir midpointDirection(const gp_Dir& a, const gp_Dir& b)
        {
            return gp_Dir(a.XYZ() + b.XYZ()); // gp_Dir's constructor normalizes.
        }

        std::vector<gp_Dir> buildOctahedronDirections()
        {
            // Index convention: 0=+X, 1=-X, 2=+Y, 3=-Y, 4=+Z, 5=-Z.
            std::vector<gp_Dir>             vertices{gp_Dir(1, 0, 0), gp_Dir(-1, 0, 0), gp_Dir(0, 1, 0),
                                         gp_Dir(0, -1, 0), gp_Dir(0, 0, 1), gp_Dir(0, 0, -1)};
            std::vector<std::array<int, 3>> faces{
                {0, 2, 4}, {2, 1, 4}, {1, 3, 4}, {3, 0, 4}, // the 4 faces around +Z
                {2, 0, 5},
                {1, 2, 5},
                {3, 1, 5},
                {0, 3, 5}, // the 4 faces around -Z
            };

            for (int level = 0; level < 3; ++level)
            {
                // Shares each edge's midpoint between its two faces - every vertex this
                // builds ends up computed (and stored) exactly once, not once per face.
                std::map<std::pair<int, int>, int> midpointCache;
                auto                               getMidpoint = [&](int i, int j) -> int {
                    const auto key = std::minmax(i, j);
                    const auto it  = midpointCache.find(key);
                    if (it != midpointCache.end())
                        return it->second;
                    vertices.push_back(
                        midpointDirection(vertices[static_cast<std::size_t>(i)], vertices[static_cast<std::size_t>(j)]));
                    const int index = static_cast<int>(vertices.size()) - 1;
                    midpointCache.emplace(key, index);
                    return index;
                };

                std::vector<std::array<int, 3>> nextFaces;
                nextFaces.reserve(faces.size() * 4);
                for (const std::array<int, 3>& face : faces)
                {
                    const int a  = face[0];
                    const int b  = face[1];
                    const int c  = face[2];
                    const int ab = getMidpoint(a, b);
                    const int bc = getMidpoint(b, c);
                    const int ca = getMidpoint(c, a);
                    nextFaces.push_back({a, ab, ca});
                    nextFaces.push_back({ab, b, bc});
                    nextFaces.push_back({ca, bc, c});
                    nextFaces.push_back({ab, bc, ca});
                }
                faces = std::move(nextFaces);
            }

            // Keep one direction per antipodal pair: n and -n are the same
            // cutting plane, just named the other way round.
            constexpr double    kAngularTolerance = 1e-9;
            std::vector<bool>   paired(vertices.size(), false);
            std::vector<gp_Dir> result;
            for (std::size_t i = 0; i < vertices.size(); ++i)
            {
                if (paired[i])
                    continue;
                result.push_back(vertices[i]);
                paired[i] = true;
                for (std::size_t j = i + 1; j < vertices.size(); ++j)
                {
                    if (!paired[j] && vertices[i].IsEqual(vertices[j].Reversed(), kAngularTolerance))
                    {
                        paired[j] = true;
                        break;
                    }
                }
            }
            return result;
        }
    } // namespace

    const std::vector<gp_Dir>& octahedronDirections()
    {
        static const std::vector<gp_Dir> directions = buildOctahedronDirections();
        return directions;
    }
} // namespace geometry::occt
