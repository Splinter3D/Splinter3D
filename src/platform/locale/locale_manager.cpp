#include "locale_manager.hpp"

#include "platform/settings/settings_registry.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <fstream>
#include <nlohmann/json.hpp>
#include <string_view>
#include <utility>
#include <vector>

namespace platform::locale
{
    namespace
    {
        // Every string of a translation file, by its dotted path ("menu.file.open").
        std::unordered_map<std::string, std::string> flattenStrings(const nlohmann::json& root)
        {
            std::unordered_map<std::string, std::string>               strings;
            std::vector<std::pair<const nlohmann::json*, std::string>> pending{{&root, ""}};
            while (!pending.empty())
            {
                auto [node, prefix] = std::move(pending.back());
                pending.pop_back();
                if (node->is_string())
                {
                    strings[prefix] = node->get<std::string>();
                    continue;
                }
                if (!node->is_object())
                    continue;
                for (const auto& [key, value] : node->items())
                {
                    std::string path = prefix;
                    if (!path.empty())
                        path += '.';
                    path += key;
                    pending.emplace_back(&value, std::move(path));
                }
            }
            return strings;
        }
    } // namespace

    LocaleManager& LocaleManager::get()
    {
        static LocaleManager instance;
        return instance;
    }

    void LocaleManager::init(const std::string& path)
    {
        m_localePath = path;

        const std::string language = detectSystemLanguage();

        setLanguage(language);
    }

    void LocaleManager::setLanguage(const std::string& language)
    {
        const std::string valid = validateLanguage(language);

        loadTranslations(valid);
        m_currentLanguage = valid;
    }

    const std::string& LocaleManager::getLanguage() const
    {
        return m_currentLanguage;
    }

    void LocaleManager::useSettings(settings::SettingsRegistry& settings)
    {
        settings.add({kLanguageSetting, "settings.section.general", "settings.general.language", "settings.general.restart", settings::Kind::Choice, "default", {{"default", "settings.general.language_system"}, {"en", "settings.languages.en"}, {"fr", "settings.languages.fr"}, {"de", "settings.languages.de"}, {"es", "settings.languages.es"}}});
        const std::string language = settings.get(kLanguageSetting);
        if (language != "default")
            setLanguage(language);
    }

    std::string LocaleManager::resolve(const std::string& setting)
    {
        return validateLanguage(setting == "default" ? detectSystemLanguage() : setting);
    }

    std::string LocaleManager::gettext(
        const std::string& key) const
    {
        const auto it = m_translations.find(key);

        if (it == m_translations.end())
            return key;

        return it->second;
    }

    void LocaleManager::loadTranslations(
        const std::string& language)
    {
        std::ifstream file(
            m_localePath + "/" + language + ".json");

        if (!file.is_open())
        {
            m_translations.clear();
            return;
        }

        try
        {
            nlohmann::json json;
            file >> json;
            m_translations = flattenStrings(json);
        }
        catch (...)
        {
            m_translations.clear();
        }
    }

    std::string LocaleManager::validateLanguage(
        const std::string& language)
    {
        static constexpr std::array<std::string_view, 4> kSupported = {"fr", "en", "es", "de"};

        std::string code = language;

        std::ranges::transform(
            code,
            code.begin(),
            [](unsigned char c) {
                return std::tolower(c);
            });

        if (code.size() > 2)
            code.resize(2);

        return std::ranges::find(kSupported, code) != kSupported.end() ? code : "en";
    }

    std::string LocaleManager::detectSystemLanguage()
    {
#if defined(_WIN32)

        char*  lang = nullptr;
        size_t size = 0;

        if (_dupenv_s(
                &lang,
                &size,
                "LANG") == 0 &&
            lang != nullptr)
        {
            std::string result(lang);

            free(lang);

            return validateLanguage(result);
        }

#else

        const char* lang =
            std::getenv("LANG");

        if (lang != nullptr)
            return validateLanguage(lang);

#endif

        return "en";
    }

    std::string tr(
        const std::string&                                         key,
        std::initializer_list<std::pair<std::string, std::string>> args)
    {
        std::string text = LocaleManager::get().gettext(key);

        for (const auto& [name, value] : args)
        {
            const std::string placeholder = "{" + name + "}";

            for (std::size_t at = text.find(placeholder); at != std::string::npos;
                 at             = text.find(placeholder, at + value.size()))
                text.replace(at, placeholder.size(), value);
        }

        return text;
    }

} // namespace platform::locale
