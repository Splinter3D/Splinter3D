#pragma once

#include "application/service/assembly_guide.hpp"
#include "application/service/model_loads.hpp"
#include "application/service/scene_geometry.hpp"
#include "application/service/scene_service.hpp"
#include "application/service/split_progress.hpp"
#include "geometry/section/joint_strain.hpp"
#include "scene_editor.hpp"
#include "task.hpp"
#include "task_manager.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace application::tasks
{
    /**
     * @brief Splitting models into parts a printer can print (see
     * docs/SECTIONING.md), as tasks: the work runs on the Dispatcher's pool,
     * with progress and cancellation.
     */

    /** @brief From this many triangles on, splitting a model has its own Dispatcher profile (see sectionOperation()). */
    inline constexpr std::size_t kLargeSectionTriangles = 200'000;

    /**
     * @brief The Dispatcher operation key of splitting a model of that many
     * triangles. Splitting a small one takes milliseconds and barely uses a
     * second core: sharing its profile would teach the Dispatcher to give big
     * ones a single worker.
     */
    [[nodiscard]] std::string sectionOperation(std::size_t triangles);

    /** @brief Whether a task that will split the model is queued or running. */
    [[nodiscard]] bool isBeingSplit(const TaskManager& tasks, service::ModelId id);

    /** @brief Where the parts of a split model are put. */
    enum class SectionLayout : std::uint8_t
    {
        Plates,    // turned to need the least support and laid on the bed; several beds side by side
        Assembled, // where they are in the model
    };

    /** @brief How to split a model. Lengths in mm. */
    struct SectionOptions
    {
        service::BuildVolume volume{};
        std::string          joint     = "pegs"; // one of jointTypeIds(); empty for flat cuts, to glue
        double               clearance = 0.2;    // gap around each joint
        double               margin    = 2.0;    // kept clear along the edges of the bed, and at the top
        bool                 orient    = true;   // turn the parts to need less support, else print them as the model stands
        SectionLayout        layout    = SectionLayout::Plates;
        /** @brief What is inside of it, for what it bears; solid by default (see service::coreOf()). */
        geometry::section::Core core{};
        /** @brief What the model bears once assembled, in its own coordinates (see service::ModelLoads); `down` is the scene's, whatever it says. */
        service::Loads loads{};
        // Whether the cuts and the joints are made for them. Else the report
        // only tells which part each goes on with: a part of a split model
        // does not bear its own alone, but with the other parts.
        bool countsLoads = true;
        /** @brief Cut the model in two along that plane of the scene, and nowhere else, whether the parts then fit the printer or not. */
        std::optional<service::Plane> plane = std::nullopt;
    };

    /** @brief What to draw a model with to show how strained it is. */
    struct StrainDrawing
    {
        service::Shape     shape;  // the model's, with smaller triangles if they were too large for that
        std::vector<float> shades; // how strained each of its nodes is, from 0 to 1
    };

    using StrainShades = std::shared_ptr<const StrainDrawing>;

    /** @brief A joint of a split model, and how strained it is once the model is assembled. */
    struct StrainedJoint
    {
        geometry::section::JointStrain joint; // in the axes of the assembly (see service::Assembly)
        std::string                    below; // the numbers of the parts it holds
        std::string                    above;
    };

    /** @brief What splitting a model gave. */
    struct SectionReport
    {
        std::string                   name;                  // of the model
        service::ModelId              source = 0;            // the model
        std::vector<service::ModelId> models;                // its parts; the model itself if it fits as it is
        std::vector<service::ModelId> dowels;                // models of the loose dowels, if any: one for each plate with some
        bool                          byHand        = false; // cut along a plane someone chose
        std::size_t                   cuts          = 0;
        std::size_t                   joints        = 0;
        std::size_t                   plates        = 0;
        double                        supportVolume = 0.0; // mm3, estimated
        std::vector<std::string>      jointTypes;          // translated: how many joints of each type, if they were chosen automatically
        std::vector<std::string>      pieces;              // translated: what the joints need besides the parts, such as magnets to buy
        std::vector<std::string>      warnings;            // translated: what to know before printing
        // With loads only:
        double                    safety = 0.0;    // how many times over the weakest joint would hold them; infinite if none bears any
        double                    strain = 0.0;    // how hard the model is worked at worst, 1 being all that is safe
        std::vector<StrainShades> shades;          // of each of `models`, if it was cut
        bool                      isLoose = false; // see StrainReport
        bool                      isSure  = true;
        // Which of `models` each force and each hold of the options went to, if it was cut:
        std::vector<std::size_t> forcesOn;
        std::vector<std::size_t> holdsOn;
        /** @brief What an assembly guide is made from (see assemblyGuideTask()); null if nothing was cut. */
        std::shared_ptr<const service::AssemblyPlan> assembly = nullptr;

        /** @brief Every model the split added: the parts, then the dowels. */
        [[nodiscard]] std::vector<service::ModelId> all() const;
    };

    /** @brief The joint types SectionOptions::joint may name, the default one first. */
    [[nodiscard]] std::vector<std::string> jointTypeIds();

    /**
     * @brief "Split <model>": replaces the model with parts that each fit the
     * printer, held together by joints. A model that already fits is only
     * placed on the bed. Cuts follow the model as it is placed in the scene:
     * turning it changes where it can be cut.
     *
     * With a plane, "Cut <model>": only cuts there. Fails if the plane does
     * not go through the model.
     *
     * @param done Told the result, on the UI thread, once the scene has changed.
     * @param progress Told what is done while it is, to show it.
     * @throws std::invalid_argument if options name an unknown joint type.
     */
    [[nodiscard]] Task sectionTask(service::SceneService&                    scene,
                                   SceneEditor&                              editor,
                                   service::ModelId                          id,
                                   const SectionOptions&                     options,
                                   std::function<void(const SectionReport&)> done     = {},
                                   std::shared_ptr<service::SplitProgress>   progress = nullptr);

    /**
     * @brief The file exportPartsTask() writes each model to: its name, less
     * what file names can't hold, never the same twice.
     */
    [[nodiscard]] std::vector<std::filesystem::path> partFiles(const service::SceneService&         scene,
                                                               const std::vector<service::ModelId>& ids,
                                                               const std::filesystem::path&         folder);

    /**
     * @brief "Export N parts": writes each model, as placed, to its own STL
     * file in folder (created if needed). No file is replaced before all are
     * written: cancelling, or running out of space, leaves the folder as it was.
     */
    [[nodiscard]] Task exportPartsTask(const service::SceneService& scene, const std::vector<service::ModelId>& ids, const std::filesystem::path& folder);
} // namespace application::tasks
