#pragma once

#include <cstdint>
#include <stdexcept>
#include <string>

namespace geometry::section
{
    /** @brief Why a model cannot be sectioned. */
    enum class Failure : std::uint8_t
    {
        NotAMesh,       // nothing to cut
        VolumeTooSmall, // no room left in the build volume for a part with its joints
        TooManyParts,   // probably the wrong unit, or the wrong printer
        CutMisses,      // the plane to cut along leaves it in one piece
        OpenSurface,    // its surface has holes: what is inside it can't be told
    };

    /** @brief Thrown when a model cannot be sectioned; `why` lets the caller say so in the user's language. */
    class SectionError : public std::runtime_error
    {
      public:
        SectionError(Failure reason, const std::string& message)
            : std::runtime_error(message)
            , why(reason)
        { }

        Failure why;
    };
} // namespace geometry::section
