#pragma once

#include "application/service/scene_geometry.hpp"
#include "application/service/scene_service.hpp"
#include "geometry/section/joint_strain.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace application::service
{
    /**
     * @brief A split model, and how it goes back together: its parts, those of
     * parts that were cut again included, and the steps in an order that works
     * (see geometry::section::assemblySteps()).
     */
    struct Assembly
    {
        struct Part
        {
            ModelId     model = 0;
            std::string number; // "03"; "03-1" for a part of that one
            Placement   assembled;
            Box3        box;        // around it, in its own axes
            std::size_t colour = 0; // one of kPartColours: as in the assembly guide, unless parts were cut again
        };

        /** @brief A dowel, or a magnet: it goes into a part before the others go on it. */
        struct Loose
        {
            Shape       shape;
            bool        isMagnet = false;
            std::size_t part     = 0; // the one it goes into
            Placement   assembled;
            Vec3        out; // unit vector: the way it comes from
            // Dowels only: the model they are in with others, and where in it.
            ModelId   model = 0;
            Placement inModel;
        };

        /** @brief Parts below, already together, and others that go on them. */
        struct Step
        {
            std::vector<std::size_t> below;
            std::vector<std::size_t> above;
            Vec3                     apart; // unit vector: where those above come from
            Vec3                     slide; // how they then move to lock, mm; null if they don't
            std::vector<std::size_t> loose; // what goes in first
            bool                     glue = false;
        };

        std::string        name;
        std::vector<Part>  parts;
        std::vector<Loose> loose;
        std::vector<Step>  steps;
        /** @brief Models that are only loose pieces: drawn one by one instead. */
        std::vector<ModelId> looseModels;

        // What it takes to tell how strained it is once whole (see tasks::assemblyStrainTask()):
        Shape                                whole;          // the model, before it was split, in its own axes
        Placement                            wholeAt;        // in those of the assembly
        std::vector<geometry::section::Bond> bonds;          // between the parts, as indices
        bool                                 isWhole = true; // no part is missing
    };

    /** @brief Where the whole model is when one of its parts is there. */
    [[nodiscard]] Placement modelPlacement(const Assembly::Part& part, const Placement& shown);

    /**
     * @brief Parts going back together by themselves, as a function of time:
     * it can be looked at forwards, backwards, or anywhere.
     *
     * At each step, parts that were not used yet leave where they lie and come
     * over the others; dowels and magnets go in; the two sides close along the
     * straight line they were cut apart on, then slide if their joints lock so.
     * Each move starts as the one before ends: parts never stop on their way.
     * All of it takes place over what still lies there. Once it is whole, the
     * model comes down in the middle of where the parts were.
     *
     * Parts that are where they were in the model, not laid out, first move
     * apart, all at once; the model ends up where it is.
     */
    class AssemblyMotion
    {
      public:
        /**
         * @param from Where each part is at first.
         * @param looseFrom Where each loose piece is; magnets are nowhere, whatever it says.
         */
        AssemblyMotion(Assembly assembly, std::vector<Placement> from, std::vector<Placement> looseFrom);

        [[nodiscard]] const Assembly& assembly() const noexcept;
        /** @brief Seconds. */
        [[nodiscard]] double duration() const noexcept;
        /** @brief When each step is over. */
        [[nodiscard]] const std::vector<double>& marks() const noexcept;

        [[nodiscard]] Placement partAt(std::size_t part, double time) const;
        /** @brief Nothing while a magnet is not there yet. */
        [[nodiscard]] std::optional<Placement> looseAt(std::size_t loose, double time) const;
        /** @brief How far a part is on its way from where it lay to the others: from 0 to 1. */
        [[nodiscard]] double wayOf(std::size_t part, double time) const;
        /** @brief Whether a part still lies where it was. */
        [[nodiscard]] bool isLying(std::size_t part, double time) const;

        /** @brief What holds all of it, from the first moment to the last. */
        [[nodiscard]] const Box3& bounds() const noexcept;
        /** @brief The same for what rests on the ground only: the parts at first, and the model they become. */
        [[nodiscard]] const Box3& restingBounds() const noexcept;

      private:
        struct Times
        {
            double place = 0.0; // the loose pieces start going in
            double join  = 0.0;
            double lock  = 0.0;
        };

        void               follow(); // where the parts are, when it is over
        void               schedule();
        void               measure();
        [[nodiscard]] bool isInPlace() const;
        // How far a part is from where it ends up, in the model's axes, because of steps to come.
        [[nodiscard]] Vec3 offsetAt(std::size_t part, double time) const;
        // Where a part would be, were it on its way no more.
        [[nodiscard]] Placement targetAt(std::size_t part, double time) const;

        Assembly                              assembly_;
        std::vector<Placement>                from_;
        std::vector<Placement>                looseFrom_;
        std::vector<std::vector<std::size_t>> stepsOver_;     // for each part, those where it is above
        std::vector<std::size_t>              stepOf_;        // for each loose piece
        Placement                             end_;           // of the model, once whole
        double                                gap_     = 0.0; // between two sides before they join, mm
        double                                lift_    = 0.0; // how far up it takes place
        bool                                  inPlace_ = false;
        std::vector<double>                   leave_;  // of each part
        std::vector<double>                   placed_; // of each loose piece: when it starts
        std::vector<Times>                    times_;  // of each step
        std::vector<double>                   marks_;
        double                                pace_     = 1.0; // how long a second of it lasts
        double                                settle_   = 0.0;
        double                                duration_ = 0.0;
        Box3                                  bounds_;
        Box3                                  resting_;
    };

    /** @brief A step in short: which parts go on which ("03", "01, 02"), a few named and the others counted. */
    struct StepNames
    {
        std::string above;
        std::string below;
    };

    [[nodiscard]] StepNames namesOf(const Assembly& assembly, std::size_t step);
} // namespace application::service
