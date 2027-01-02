#include "assembly_player.hpp"

#include "application/service/part_colours.hpp"
#include "colour.hpp"
#include "platform/threading/dispatcher.hpp"

#include <algorithm>
#include <gp_Trsf.hxx>
#include <iterator>
#include <map>
#include <utility>

namespace ui::framework::occt
{
    using application::service::Box3;
    using application::service::Footprint;
    using application::service::Standing;
    using application::service::Turned;
    using application::service::Vec3;

    namespace
    {
        constexpr int kNoSelection = -1;
    }

    AssemblyPlayer::AssemblyPlayer(occ::handle<AIS_InteractiveContext> context, application::service::AssemblyShow show)
        : context_(std::move(context))
        , show_(std::move(show))
    {
        std::map<const void*, std::shared_ptr<const PreparedMesh>> prepared; // most are alike
        const auto&                                                motions = show_.motions();
        for (std::size_t model = 0; model < motions.size(); ++model)
        {
            const auto& assembly = motions[model].assembly();
            replaced_.insert(assembly.looseModels.begin(), assembly.looseModels.end());
            for (std::size_t i = 0; i < assembly.loose.size(); ++i)
            {
                const auto& loose = assembly.loose[i];
                auto&       data  = prepared[loose.shape.mesh().get()];
                if (!data)
                    data = prepareMesh(loose.shape);
                const occ::handle<MeshPresentation> drawn = new MeshPresentation(loose.shape.value());
                drawn->setPending(1);
                drawn->setPrepared(1, data);
                paintPlastic(*drawn, toQuantity(loose.isMagnet ? application::service::kMagnetColour : application::service::kDowelColour));
                pieces_.push_back({model, i, drawn});
            }
        }
    }

    AssemblyPlayer::~AssemblyPlayer()
    {
        for (const auto& piece : pieces_)
            context_->Remove(piece.drawn, false);
    }

    application::service::AssemblyShow& AssemblyPlayer::show() noexcept
    {
        return show_;
    }

    const application::service::AssemblyShow& AssemblyPlayer::show() const noexcept
    {
        return show_;
    }

    bool AssemblyPlayer::replaces(ModelId model) const
    {
        return replaced_.contains(model);
    }

    std::optional<application::service::Rgb> AssemblyPlayer::colourOf(ModelId model) const
    {
        for (const auto& motion : show_.motions())
        {
            const auto& parts = motion.assembly().parts;
            if (const auto part = std::ranges::find(parts, model, &application::service::Assembly::Part::model); part != parts.end())
                return application::service::kPartColours.at(part->colour);
        }
        return std::nullopt;
    }

    std::vector<std::pair<AssemblyPlayer::ModelId, application::service::Transform>> AssemblyPlayer::places() const
    {
        std::vector<std::pair<ModelId, application::service::Transform>> places;
        for (std::size_t model = 0; model < show_.motions().size(); ++model)
        {
            const auto&  motion = show_.motions()[model];
            const double time   = show_.timeOf(model);
            for (std::size_t part = 0; part < motion.assembly().parts.size(); ++part)
                places.emplace_back(motion.assembly().parts[part].model, toTransform(motion.partAt(part, time)));
        }
        return places;
    }

    std::optional<application::service::Transform> AssemblyPlayer::placeOf(ModelId model) const
    {
        for (std::size_t i = 0; i < show_.motions().size(); ++i)
        {
            const auto& motion = show_.motions()[i];
            const auto& parts  = motion.assembly().parts;
            if (const auto part = std::ranges::find(parts, model, &application::service::Assembly::Part::model); part != parts.end())
                return toTransform(motion.partAt(static_cast<std::size_t>(std::distance(parts.begin(), part)), show_.timeOf(i)));
        }
        return std::nullopt;
    }

    void AssemblyPlayer::placeLoose()
    {
        for (auto& piece : pieces_)
        {
            const auto at = show_.motions()[piece.model].looseAt(piece.loose, show_.timeOf(piece.model));
            if (at)
                context_->SetLocation(piece.drawn, TopLoc_Location(application::service::toTrsf(toTransform(*at))));
            if (at.has_value() == piece.isShown)
                continue;
            piece.isShown = at.has_value();
            if (piece.isShown)
                context_->Display(piece.drawn, AIS_Shaded, kNoSelection, false);
            else
                context_->Erase(piece.drawn, false);
        }
    }

    Box3 AssemblyPlayer::bounds() const
    {
        Box3 all;
        for (const auto& motion : show_.motions())
            all.add(motion.bounds());
        return all;
    }

    Box3 AssemblyPlayer::restingBounds() const
    {
        Box3 all;
        for (const auto& motion : show_.motions())
            all.add(motion.restingBounds());
        return all;
    }

    void AssemblyPlayer::learnShadows(const std::function<application::service::Shape(ModelId)>& shapeOf, const std::vector<Model>& others,
                                      const std::function<void(std::function<void()>)>& runOnUi, std::function<void()> onKnown)
    {
        auto                ground = std::make_shared<Ground>();
        std::vector<Turned> turned; // the parts, twice each, then what stays as it is
        for (const auto& motion : show_.motions())
        {
            auto& feet = ground->parts.emplace_back();
            for (std::size_t part = 0; part < motion.assembly().parts.size(); ++part)
            {
                const auto shape = shapeOf(motion.assembly().parts[part].model);
                const auto lying = toTransform(motion.partAt(part, 0.0));
                const auto whole = toTransform(motion.partAt(part, motion.duration()));
                feet.push_back({.lying = application::service::placementOf(lying).rotation, .whole = application::service::placementOf(whole).rotation, .lyingPrint = nullptr, .wholePrint = nullptr});
                turned.push_back({shape, lying});
                turned.push_back({shape, whole});
            }
        }
        for (const auto& piece : pieces_)
        {
            const auto& motion = show_.motions()[piece.model];
            if (const auto at = motion.looseAt(piece.loose, 0.0))
                turned.push_back({motion.assembly().loose[piece.loose].shape, toTransform(*at)});
        }
        turned.insert(turned.end(), others.begin(), others.end());

        auto work = [ground, turned = std::move(turned)] {
            auto        prints = application::service::footprintsOf(turned);
            std::size_t next   = 0;
            for (auto& feet : ground->parts)
                for (auto& foot : feet)
                {
                    foot.lyingPrint = std::make_shared<const Footprint>(std::move(prints[next]));
                    foot.wholePrint = std::make_shared<const Footprint>(std::move(prints[next + 1]));
                    next += 2;
                }
            for (; next < prints.size(); ++next)
            {
                const auto& at = turned[next].transform;
                ground->prints.push_back(std::move(prints[next]));
                ground->moves.push_back({at.moveX, at.moveY, at.moveZ});
            }
        };
        auto& dispatcher = platform::threading::Dispatcher::getInstance();
        if (!runOnUi)
        {
            dispatcher.run(application::service::kFootprintOperation, work);
            ground_ = std::move(ground);
            return;
        }
        dispatcher.submit(application::service::kFootprintOperation, [this, work = std::move(work), ground, runOnUi = runOnUi, alive = std::weak_ptr(alive_), onKnown = std::move(onKnown)] {
            work();
            runOnUi([this, ground, alive, onKnown] {
                if (alive.expired())
                    return;
                ground_ = ground;
                onKnown();
            });
        });
    }

    std::optional<std::vector<Standing>> AssemblyPlayer::standing(const std::function<bool(ModelId)>& isShown) const
    {
        if (!ground_)
            return std::nullopt;
        std::vector<Standing> all;
        for (std::size_t model = 0; model < show_.motions().size(); ++model)
        {
            const auto&  motion = show_.motions()[model];
            const double time   = show_.timeOf(model);
            for (std::size_t i = 0; i < motion.assembly().parts.size(); ++i)
            {
                const auto& part = motion.assembly().parts[i];
                if (!isShown(part.model))
                    continue;
                // On its way it turns from one to the other: halfway, it is too high for its shadow to tell.
                const auto& foot   = ground_->parts[model][i];
                const bool  isGone = motion.wayOf(i, time) >= 0.5;
                const Vec3  middle = part.box.center();
                all.push_back({(isGone ? foot.wholePrint : foot.lyingPrint).get(), motion.partAt(i, time)(middle) - (isGone ? foot.whole : foot.lying) * middle});
            }
        }
        // The dowels first, in the same order as their prints; once on its way, one is too small for its shadow to be missed.
        std::size_t next = 0;
        for (const auto& piece : pieces_)
        {
            const auto& motion = show_.motions()[piece.model];
            const auto  before = motion.looseAt(piece.loose, 0.0);
            if (!before)
                continue;
            if (const auto now = motion.looseAt(piece.loose, show_.timeOf(piece.model)); now && length(now->move - before->move) < 1e-6)
                all.push_back({&ground_->prints[next], ground_->moves[next]});
            ++next;
        }
        for (; next < ground_->prints.size(); ++next)
            all.push_back({&ground_->prints[next], ground_->moves[next]});
        return all;
    }
} // namespace ui::framework::occt
