#pragma once

#include "application/service/paint.hpp"
#include "application/service/scene_geometry.hpp"
#include "geometry/occt/progress.hpp"
#include "platform/benchmark/benchmark.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace application::service
{
    /**
     * @brief Identifies a model for as long as it exists, unlike its index,
     * which shifts when an earlier model is removed. Never reused; 0 is never
     * a valid id.
     */
    using ModelId = std::uint64_t;

    /**
     * @brief The set of models currently open, with their display names and
     * placements.
     *
     * This is the single source of truth for what is loaded and where each
     * model sits; ui/ only mirrors it on screen (see ModelViewerPanel). Models
     * are kept in load order and addressed by index; several operations also
     * accept kAllModels to target every model at once.
     */
    class SceneService
    {
      public:
        /// Target index meaning "every loaded model".
        static constexpr int kAllModels = -1;

        struct Model
        {
            ModelId                   id = 0;
            std::string               name;
            geometry::occt::Shape     shape;
            geometry::occt::Transform transform;
            // Its B-Rep (a face per triangle), built on demand by a conversion
            // task for operations that need real topology. Empty until then.
            std::optional<geometry::occt::Shape> brep;
            platform::benchmark::Duration        loadDuration{};
            // What its shape was scaled by since it came in.
            Linear stretch;
            // The colours of its triangles; null if none has any.
            std::shared_ptr<const Paint> paint;
        };

        /** @brief What a change of a model's size or colours gives it, all at once. */
        struct Form
        {
            geometry::occt::Shape        shape;
            geometry::occt::Transform    transform;
            Linear                       stretch;
            std::shared_ptr<const Paint> paint;
        };

        /**
         * @brief Imports an STL file and appends it to the scene.
         *
         * The import is timed: the duration is kept in Model::loadDuration and
         * logged (platform::logger::clog) as "[scene] imported ...".
         *
         * @return Index of the new model.
         * @throws std::invalid_argument / std::runtime_error from Shape::fromSTL.
         */
        std::size_t load(const std::filesystem::path& path);

        /**
         * @brief Appends an already-built shape to the scene.
         *
         * @param name Display name; made unique with a " (2)", " (3)", ...
         * suffix if another model already uses it.
         * @param shape The model's geometry.
         * @param id An id from reserveId(), or 0 to take a new one.
         * @param loadDuration How long importing it took, if it was imported.
         * @return Index of the new model.
         */
        std::size_t add(const std::string&            name,
                        geometry::occt::Shape         shape,
                        ModelId                       id           = 0,
                        platform::benchmark::Duration loadDuration = {});

        /**
         * @brief Puts a model back exactly as it was (id, name, placement,
         * ...) at index (the end if past it), e.g. to undo its removal. Its
         * name is kept as is: the caller makes sure no other model has it.
         *
         * @return Index of the model.
         */
        std::size_t insert(Model model, std::size_t index);

        /**
         * @brief name without the " (2)", " (3)", ... add() appends to tell
         * models apart: what a copy of that model is named after.
         */
        [[nodiscard]] static std::string baseName(const std::string& name);

        /**
         * @brief Takes the next model id without adding a model, so work that
         * will add one later (a background import) can be referred to now.
         */
        [[nodiscard]] ModelId reserveId(std::string pendingName = {});

        /** @brief The name a reserved id was given (its file, while importing); empty if none. */
        [[nodiscard]] std::string reservedName(ModelId id) const;

        /**
         * @brief Ids reserved but not added yet (imports still running, or
         * that failed), so a task on "every model" can wait for them too.
         */
        [[nodiscard]] const std::vector<ModelId>& reservedIds() const noexcept;

        /** @brief Caches the B-Rep of a model (see Model::brep); false if there is no such model. */
        bool setBRep(ModelId id, geometry::occt::Shape bRep);

        /**
         * @brief Replaces a model's shape with the same geometry stored
         * differently (e.g. another mesh precision): its placement and B-Rep
         * stay. False if there is no such model.
         */
        bool setShape(ModelId id, geometry::occt::Shape shape);

        /**
         * @brief Gives a model another form. Its B-Rep is forgotten, if the
         * shape changes. False if there is no such model.
         */
        bool setForm(ModelId id, Form form);

        /** @brief The model's cached B-Rep, or nullptr if not converted (or no such model). */
        [[nodiscard]] const geometry::occt::Shape* brep(ModelId id) const noexcept;

        /** @brief Gives up a reserved id that will never be added (a failed or cancelled import). */
        void releaseId(ModelId id);

        /// Removes every model.
        void clear() noexcept;

        /**
         * @brief Removes one model; the following ones shift down by one index.
         *
         * @return false (and changes nothing) if the index is out of range.
         */
        bool remove(int index);

        /** @brief Removes the model with this id; false if there is none. */
        bool removeById(ModelId id);

        /** @brief The model with this id, or nullptr once it was removed. */
        [[nodiscard]] const Model* find(ModelId id) const noexcept;

        /** @brief Current index of the model with this id, if it still exists. */
        [[nodiscard]] std::optional<std::size_t> indexOf(ModelId id) const noexcept;

        /** @brief Ids of every model, in load order. */
        [[nodiscard]] std::vector<ModelId> ids() const;

        [[nodiscard]] bool        empty() const noexcept;
        [[nodiscard]] std::size_t size() const noexcept;

        [[nodiscard]] const std::vector<Model>& models() const noexcept;

        /// Display names of every model, in load order.
        [[nodiscard]] std::vector<std::string> names() const;

        /**
         * @brief Returns the placement of one model; identity for kAllModels
         * or an out-of-range index.
         */
        [[nodiscard]] geometry::occt::Transform transform(int targetIndex) const;

        /**
         * @brief Replaces the placement of one model, or of every model with
         * kAllModels.
         *
         * @return false (and changes nothing) if the scene is empty or the
         * index is out of range.
         */
        bool setTransform(int targetIndex, const geometry::occt::Transform& placement);

        /** @brief Replaces the placement of the model with this id; false if there is none. */
        bool setTransformById(ModelId id, const geometry::occt::Transform& placement);

        /**
         * @brief Writes the scene to an STL file.
         *
         * @return false if the scene is empty or the file could not be written.
         */
        [[nodiscard]] bool saveSTL(const std::filesystem::path& path) const;

      private:
        [[nodiscard]] bool        isValidIndex(int index) const noexcept;
        [[nodiscard]] std::string uniqueName(const std::string& base) const;

        std::vector<Model>             models_;
        ModelId                        nextId_ = 1;
        std::vector<ModelId>           reserved_;
        std::map<ModelId, std::string> reservedNames_;
    };

    /**
     * @brief Frees shape on a pool thread. A converted B-Rep holds millions of
     * OCCT objects; freeing it on the UI thread would freeze it for seconds.
     *
     * @param shape The shape to free; a null shape is ignored.
     */
    void releaseInBackground(geometry::occt::Shape shape);

    /// The Dispatcher operation click indices are built under, by the viewer and batch mode alike (one learned profile).
    inline constexpr const char* kPickIndexOperation = "viewer.pick_index";

    /// Dispatcher operation: the box around a large model as it is placed.
    inline constexpr const char* kBoundsOperation = "viewer.bounds";
    /// The Dispatcher operation a large mesh's display data (normals, GPU buffers) is prepared under, off the UI thread.
    inline constexpr const char* kDisplayPrepareOperation = "viewer.display.prepare";
    /// Telemetry: the display step's work on the UI thread, with its longest frame (how long the UI froze).
    inline constexpr const char* kDisplayOperation = "viewer.display";
    /// Telemetry: a new model's import plus its display, until it shows (time to model shown).
    inline constexpr const char* kModelShownOperation = "model.shown";

    /**
     * @brief The click index of a model's shape (MeshPickIndex::build()),
     * spread over the workers of the Dispatcher run it is called in (one
     * thread outside a run): run it under kPickIndexOperation. Tells the
     * run's telemetry sample the shape's triangle count. nullptr if the
     * shape has no triangles.
     */
    [[nodiscard]] std::shared_ptr<const MeshPickIndex> buildPickIndex(const Shape& shape);

    /**
     * @brief The slow half of exportSTL(): meshes and writes a uniquely named
     * temporary file next to path, and returns it (empty on failure or
     * cancellation, leaving nothing behind). path itself is not touched.
     */
    [[nodiscard]] std::optional<std::filesystem::path> writeSTLTemporary(
        const std::vector<SceneService::Model>& models,
        const std::filesystem::path&            path,
        const geometry::occt::ProgressRange&    progress = geometry::occt::ProgressRange());

    /** @brief The quick half: renames temporary over path; on failure deletes it and returns false. */
    [[nodiscard]] bool commitSTLTemporary(const std::filesystem::path& temporary, const std::filesystem::path& path);

    /**
     * @brief Writes models (each placed at its transform) to one STL file.
     *
     * Meshes a copy of them if needed (the models' own shapes are never
     * changed), writes a uniquely named `<path>.<n>.tmp` and renames it over path, so
     * path is never left half-written: on failure or cancellation (a user
     * break on progress) the temporary file is deleted and path is untouched.
     *
     * @param models The models to write.
     * @param path The STL file to write.
     * @param progress Receives the progress; a user break on it cancels the export.
     * @return false if models is empty, the write failed or it was cancelled.
     */
    [[nodiscard]] bool exportSTL(const std::vector<SceneService::Model>& models,
                                 const std::filesystem::path&            path,
                                 const geometry::occt::ProgressRange&    progress = geometry::occt::ProgressRange());
} // namespace application::service
