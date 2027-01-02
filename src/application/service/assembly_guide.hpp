#pragma once

#include "geometry/occt/shape.hpp"
#include "geometry/section/assembly.hpp"
#include "geometry/section/build_volume.hpp"
#include "geometry/section/monitor.hpp"
#include "geometry/section/placement.hpp"

#include <cstddef>
#include <initializer_list>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace application::service
{
    /** @brief A split model: its parts, and all it takes to tell how they go together. */
    struct AssemblyPlan
    {
        struct Part
        {
            std::string                  number; // "03", as in the name of its model
            geometry::occt::Shape        shape;  // around its own middle
            geometry::section::Placement assembled;
            geometry::section::Placement printed; // on its plate
            std::size_t                  plate = 0;
            geometry::section::Vec3      size; // as printed, mm
            geometry::section::Box3      box;  // around its shape, as that is
        };

        /** @brief Where a dowel is in the model it is in with others (see tasks::SectionReport::dowels). */
        struct Dowel
        {
            std::size_t                  model = 0; // as an index
            geometry::section::Placement inModel;
        };

        std::string                                name; // of the model
        geometry::section::BuildVolume             volume;
        bool                                       onPlates = true; // the parts were laid out as they are to be printed
        std::size_t                                plates   = 0;
        std::vector<Part>                          parts;
        std::vector<geometry::section::Connection> connections;
        std::vector<geometry::section::LooseItem>  loose;
        std::vector<Dowel>                         dowels;           // for each of `loose`; magnets are in no model
        geometry::occt::Shape                      model;            // as it was, in its own axes
        geometry::section::Placement               source;           // of the model, in the scene, when it was split
        bool                                       isScaled = false; // it was no longer as large as when it came in, as a part of another may be
    };

    /** @brief How many pieces of each kind and size the joints need, dowels first: two magnets for each of their joints. */
    [[nodiscard]] std::vector<std::pair<geometry::section::LoosePiece, std::size_t>> looseCounts(std::span<const geometry::section::LooseItem> loose);

    /** @brief A loose piece's diameter and length, mm: "6 \u00d7 15". */
    [[nodiscard]] std::string sizeOf(const geometry::section::LoosePiece& piece);

    /**
     * @brief The texts of a guide in the application's language, read when
     * this is made: on the UI thread, the only one that changes the language.
     */
    class GuideTexts
    {
      public:
        GuideTexts();

        /** @brief The text of "guide.<key>", its "{name}" replaced. */
        [[nodiscard]] std::string operator()(const std::string& key, std::initializer_list<std::pair<std::string, std::string>> args = {}) const;

      private:
        std::map<std::string, std::string> texts_;
    };

    /**
     * @brief Instructions to put split models back together, as a PDF file:
     * see docs/SECTIONING.md for what is in it.
     *
     * For each model: what it will look like, a map of each plate with the
     * number of each part, a list of the parts and of what else is needed, and
     * a numbered step for each cut to undo.
     *
     * @param monitor Its cancellation throws geometry::section::Cancelled.
     */
    [[nodiscard]] std::string assemblyGuide(std::span<const std::shared_ptr<const AssemblyPlan>> plans, const GuideTexts& texts,
                                            const geometry::section::Monitor& monitor = {});
} // namespace application::service
