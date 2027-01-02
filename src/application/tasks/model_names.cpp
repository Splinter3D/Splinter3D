#include "model_names.hpp"

#include "platform/locale/locale_manager.hpp"

#include <algorithm>
#include <string_view>

namespace application::tasks
{
    std::string lowercase(std::string text)
    {
        std::ranges::transform(text, text.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
        return text;
    }

    std::string stemOf(const std::string& name)
    {
        constexpr std::string_view kExtension = ".stl";
        std::string                base       = service::SceneService::baseName(name);
        if (base.size() > kExtension.size() && lowercase(base).ends_with(kExtension))
            return base.substr(0, base.size() - kExtension.size());
        return base;
    }

    std::string nameOf(const service::SceneService& scene, service::ModelId id)
    {
        const auto* model = scene.find(id);
        return model != nullptr ? model->name : platform::locale::tr("tasks.model_fallback");
    }
} // namespace application::tasks
