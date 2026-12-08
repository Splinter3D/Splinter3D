#include "selection.hpp"

#include <algorithm>
#include <iterator>
#include <utility>

namespace application::service
{
    void Selection::selectOnly(ModelId id)
    {
        if (ids_.size() == 1 && ids_.front() == id)
            return;
        ids_ = {id};
        notify();
    }

    void Selection::set(const std::vector<ModelId>& selected)
    {
        // Each id once, in its first place.
        std::vector<ModelId> unique;
        std::ranges::copy_if(selected, std::back_inserter(unique),
                             [&](ModelId id) { return std::ranges::find(unique, id) == unique.end(); });
        if (unique == ids_)
            return;
        ids_ = std::move(unique);
        notify();
    }

    void Selection::toggle(ModelId id)
    {
        if (!remove(id))
        {
            ids_.push_back(id);
            notify();
        }
    }

    void Selection::clear()
    {
        if (ids_.empty())
            return;
        ids_.clear();
        notify();
    }

    bool Selection::remove(ModelId id)
    {
        const auto found = std::ranges::find(ids_, id);
        if (found == ids_.end())
            return false;
        ids_.erase(found);
        notify();
        return true;
    }

    void Selection::retainOnly(const std::vector<ModelId>& existing)
    {
        const auto gone = std::ranges::remove_if(ids_, [&](ModelId id) {
                              return std::ranges::find(existing, id) == existing.end();
                          }).begin();
        if (gone == ids_.end())
            return;
        ids_.erase(gone, ids_.end());
        notify();
    }

    bool Selection::contains(ModelId id) const noexcept
    {
        return std::ranges::find(ids_, id) != ids_.end();
    }

    const std::vector<ModelId>& Selection::ids() const noexcept
    {
        return ids_;
    }

    std::size_t Selection::size() const noexcept
    {
        return ids_.size();
    }

    bool Selection::empty() const noexcept
    {
        return ids_.empty();
    }

    void Selection::setOnChanged(std::function<void()> callback)
    {
        onChanged_ = std::move(callback);
    }

    void Selection::notify() const
    {
        if (onChanged_)
            onChanged_();
    }
} // namespace application::service
