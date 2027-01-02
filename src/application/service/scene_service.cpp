#include "scene_service.hpp"

#include "geometry/occt/path.hpp"
#include "geometry/occt/stl_writer.hpp"
#include "platform/logger/logger.hpp"
#include "platform/telemetry/sample.hpp"
#include "platform/threading/dispatcher.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace application::service
{
    std::size_t SceneService::load(const std::filesystem::path& path)
    {
        std::optional<platform::benchmark::Report> report;

        auto              shape     = platform::benchmark::measure(&report, platform::benchmark::Metrics::ALL,
                                                                   [&] { return geometry::occt::Shape::fromSTL(path); });
        const std::size_t index     = add(geometry::occt::toUtf8(path.filename()), std::move(shape));
        const auto        measured  = report.value_or(platform::benchmark::Report{});
        models_[index].loadDuration = measured.time.value_or(platform::benchmark::Duration::zero());
        platform::logger::clog("[scene] imported '", models_[index].name, "' from ", geometry::occt::toUtf8(path),
                               " (", measured, ")");
        return index;
    }

    std::size_t SceneService::add(const std::string&            name,
                                  geometry::occt::Shape         shape,
                                  ModelId                       id,
                                  platform::benchmark::Duration loadDuration)
    {
        Model model;
        model.id           = id != 0 ? id : nextId_++;
        nextId_            = std::max(nextId_, model.id + 1);
        model.name         = uniqueName(name);
        model.shape        = std::move(shape);
        model.loadDuration = loadDuration;
        std::erase(reserved_, model.id);
        reservedNames_.erase(model.id);
        models_.push_back(std::move(model));
        return models_.size() - 1;
    }

    std::size_t SceneService::insert(Model model, std::size_t index)
    {
        index   = std::min(index, models_.size());
        nextId_ = std::max(nextId_, model.id + 1);
        std::erase(reserved_, model.id);
        reservedNames_.erase(model.id);
        models_.insert(models_.begin() + static_cast<std::ptrdiff_t>(index), std::move(model));
        return index;
    }

    ModelId SceneService::reserveId(std::string pendingName)
    {
        reserved_.push_back(nextId_);
        if (!pendingName.empty())
            reservedNames_.emplace(nextId_, std::move(pendingName));
        return nextId_++;
    }

    std::string SceneService::reservedName(ModelId id) const
    {
        const auto found = reservedNames_.find(id);
        return found != reservedNames_.end() ? found->second : std::string();
    }

    bool SceneService::setBRep(ModelId id, geometry::occt::Shape bRep)
    {
        const auto index = indexOf(id);
        if (!index)
            return false;
        if (auto& old = models_[*index].brep)
            releaseInBackground(std::move(*old));
        models_[*index].brep = std::move(bRep);
        return true;
    }

    bool SceneService::setShape(ModelId id, geometry::occt::Shape shape)
    {
        const auto index = indexOf(id);
        if (!index)
            return false;
        auto& model = models_[*index];
        model.shape = std::move(shape);
        if (model.paint && model.paint->size() != static_cast<std::size_t>(model.shape.triangleCount()))
            model.paint.reset(); // that of other triangles
        return true;
    }

    bool SceneService::setForm(ModelId id, Form form)
    {
        const auto index = indexOf(id);
        if (!index)
            return false;
        auto& model = models_[*index];
        if (!model.shape.value().IsSame(form.shape.value()) && model.brep)
        {
            releaseInBackground(std::move(*model.brep));
            model.brep.reset();
        }
        model.shape     = std::move(form.shape);
        model.transform = form.transform;
        model.stretch   = form.stretch;
        model.paint     = std::move(form.paint);
        return true;
    }

    const geometry::occt::Shape* SceneService::brep(ModelId id) const noexcept
    {
        const Model* model = find(id);
        return model != nullptr && model->brep ? &*model->brep : nullptr;
    }

    void SceneService::releaseId(ModelId id)
    {
        std::erase(reserved_, id);
        reservedNames_.erase(id);
    }

    const std::vector<ModelId>& SceneService::reservedIds() const noexcept
    {
        return reserved_;
    }

    bool SceneService::removeById(ModelId id)
    {
        const auto index = indexOf(id);
        if (!index)
            return false;
        if (auto& cached = models_[*index].brep)
            releaseInBackground(std::move(*cached));
        models_.erase(models_.begin() + static_cast<std::ptrdiff_t>(*index));
        return true;
    }

    const SceneService::Model* SceneService::find(ModelId id) const noexcept
    {
        const auto index = indexOf(id);
        return index ? &models_[*index] : nullptr;
    }

    std::optional<std::size_t> SceneService::indexOf(ModelId id) const noexcept
    {
        const auto found = std::ranges::find(models_, id, &Model::id);
        if (found == models_.end())
            return std::nullopt;
        return static_cast<std::size_t>(found - models_.begin());
    }

    std::vector<ModelId> SceneService::ids() const
    {
        std::vector<ModelId> result(models_.size());
        std::ranges::transform(models_, result.begin(), &Model::id);
        return result;
    }

    bool SceneService::setTransformById(ModelId id, const geometry::occt::Transform& placement)
    {
        const auto index = indexOf(id);
        if (!index)
            return false;
        models_[*index].transform = placement;
        return true;
    }

    void SceneService::clear() noexcept
    {
        for (auto& model : models_)
            if (model.brep)
                releaseInBackground(std::move(*model.brep));
        models_.clear();
    }

    bool SceneService::remove(int index)
    {
        if (!isValidIndex(index))
            return false;
        if (auto& cached = models_[static_cast<std::size_t>(index)].brep)
            releaseInBackground(std::move(*cached));
        models_.erase(models_.begin() + index);
        return true;
    }

    bool SceneService::empty() const noexcept
    {
        return models_.empty();
    }

    std::size_t SceneService::size() const noexcept
    {
        return models_.size();
    }

    const std::vector<SceneService::Model>& SceneService::models() const noexcept
    {
        return models_;
    }

    std::vector<std::string> SceneService::names() const
    {
        std::vector<std::string> result(models_.size());
        std::ranges::transform(models_, result.begin(), &Model::name);
        return result;
    }

    geometry::occt::Transform SceneService::transform(int targetIndex) const
    {
        if (!isValidIndex(targetIndex))
            return {};
        return models_[static_cast<std::size_t>(targetIndex)].transform;
    }

    bool SceneService::setTransform(int targetIndex, const geometry::occt::Transform& placement)
    {
        if (targetIndex == kAllModels && !models_.empty())
        {
            for (auto& model : models_)
                model.transform = placement;
            return true;
        }
        if (!isValidIndex(targetIndex))
            return false;
        models_[static_cast<std::size_t>(targetIndex)].transform = placement;
        return true;
    }

    bool SceneService::saveSTL(const std::filesystem::path& path) const
    {
        return exportSTL(models_, path);
    }

    bool SceneService::isValidIndex(int index) const noexcept
    {
        return index >= 0 && static_cast<std::size_t>(index) < models_.size();
    }

    // Disambiguates two models loaded from files with the same name (e.g.
    // imported from different folders) so the target dropdown never shows
    // duplicate entries.
    std::string SceneService::baseName(const std::string& name)
    {
        // " (" digits ")" at the end, with something before it.
        if (name.size() < 4 || name.back() != ')')
            return name;
        const auto open = name.rfind(" (");
        if (open == std::string::npos || open == 0 || open + 4 > name.size()) // at least one digit
            return name;
        const auto digits = std::string_view(name).substr(open + 2, name.size() - open - 3);
        if (!std::ranges::all_of(digits, [](char c) { return c >= '0' && c <= '9'; }))
            return name;
        return name.substr(0, open);
    }

    std::string SceneService::uniqueName(const std::string& base) const
    {
        const auto taken = [this](const std::string& name) {
            return std::ranges::any_of(models_,
                                       [&](const Model& model) { return model.name == name; });
        };

        std::string candidate = base;
        for (int suffix = 2; taken(candidate); ++suffix)
            candidate = base + " (" + std::to_string(suffix) + ")";
        return candidate;
    }

    std::optional<std::filesystem::path> writeSTLTemporary(const std::vector<SceneService::Model>& models,
                                                           const std::filesystem::path&            path,
                                                           const geometry::occt::ProgressRange&    progress)
    {
        if (models.empty())
            return std::nullopt;

        // Every model, each placed where the viewer shows it.
        std::vector<geometry::occt::PlacedShape> placed(models.size());
        std::ranges::transform(models, placed.begin(), [](const SceneService::Model& model) {
            return geometry::occt::PlacedShape{&model.shape, model.transform};
        });

        // Unique, so two exports to the same path never write the same file.
        static std::atomic<std::uint64_t> counter{0};
        std::filesystem::path             temporary = path;
        temporary += "." + std::to_string(std::random_device{}()) + "-" + std::to_string(counter++) + ".tmp";
        // Spread over the workers of the export task this runs in (one thread elsewhere).
        const auto parallelFor = [](std::size_t first, std::size_t last, const std::function<void(std::size_t)>& body) {
            platform::threading::Dispatcher::getInstance().parallelFor(first, last, body);
        };
        if (!geometry::occt::writeSTL(placed, temporary, progress, parallelFor))
        {
            std::error_code ec;
            std::filesystem::remove(temporary, ec);
            return std::nullopt;
        }
        return temporary;
    }

    std::shared_ptr<const MeshPickIndex> buildPickIndex(const Shape& shape)
    {
        // The input size telemetry compares costs by (in the run's sample, if the user opted in).
        platform::telemetry::annotate("triangles", static_cast<double>(shape.triangleCount()));
        return MeshPickIndex::build(shape, [](std::size_t first, std::size_t last, const std::function<void(std::size_t)>& body) {
            platform::threading::Dispatcher::getInstance().parallelFor(first, last, body);
        });
    }

    void releaseInBackground(geometry::occt::Shape shape)
    {
        if (shape.isNull())
            return;
        try
        {
            const auto holder = std::make_shared<geometry::occt::Shape>(std::move(shape));
            // post(), not submit(): freeing memory takes no CPU budget, and
            // must not make tasks wait for workers.
            platform::threading::Dispatcher::getInstance().post([holder] { *holder = geometry::occt::Shape(); });
        }
        catch (...) // NOLINT(bugprone-empty-catch): out of memory, see below
        {
            // Out of memory: it is freed here, on this thread, instead.
        }
    }

    bool commitSTLTemporary(const std::filesystem::path& temporary, const std::filesystem::path& path)
    {
        // POSIX replaces atomically. Windows (MoveFileExW) refuses with a
        // sharing violation while another export is replacing the same file,
        // or something holds it open for a moment: retry for up to ~1 s.
        constexpr int                       kAttempts = 100;
        constexpr std::chrono::milliseconds kBackoff{10};
        std::error_code                     ec;
        for (int attempt = 0; attempt < kAttempts; ++attempt)
        {
            std::filesystem::rename(temporary, path, ec);
            if (!ec)
                return true;
            std::this_thread::sleep_for(kBackoff);
        }
        std::filesystem::remove(temporary, ec);
        return false;
    }

    bool exportSTL(const std::vector<SceneService::Model>& models,
                   const std::filesystem::path&            path,
                   const geometry::occt::ProgressRange&    progress)
    {
        const auto temporary = writeSTLTemporary(models, path, progress);
        return temporary && commitSTLTemporary(*temporary, path);
    }
} // namespace application::service
