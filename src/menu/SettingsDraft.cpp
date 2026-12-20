#include "SettingsDraft.h"

namespace SPS::Menu {

Core::Settings SettingsDraft::View(const Core::Settings& live) const
{
    std::scoped_lock lock(lock_);
    return pending_ ? pending_->value : live;
}

void SettingsDraft::Edit(const Core::Settings& value)
{
    std::scoped_lock lock(lock_);
    // A new ticket also retires a hand-over that has not started yet.
    pending_ = Pending{ value, nextTicket_++, false, false };
}

std::optional<std::uint64_t> SettingsDraft::TakeReady(bool controlHeld)
{
    std::scoped_lock lock(lock_);
    if (controlHeld || !pending_ || pending_->queued) return std::nullopt;
    pending_->queued = true;
    return pending_->ticket;
}

std::optional<Core::Settings> SettingsDraft::Begin(std::uint64_t ticket) const
{
    std::scoped_lock lock(lock_);
    if (!pending_ || pending_->ticket != ticket) return std::nullopt;
    return pending_->value;
}

void SettingsDraft::Finish(std::uint64_t ticket, const Core::Settings& previous)
{
    std::scoped_lock lock(lock_);
    const bool current = pending_ && pending_->ticket == ticket;
    if (current && pending_->undo) undo_.reset();
    else undo_ = previous;
    if (current) pending_.reset();
}

void SettingsDraft::Discard(std::uint64_t ticket)
{
    std::scoped_lock lock(lock_);
    if (pending_ && pending_->ticket == ticket) pending_.reset();
}

bool SettingsDraft::CanUndo() const
{
    std::scoped_lock lock(lock_);
    return undo_.has_value() && !pending_;
}

void SettingsDraft::RequestUndo()
{
    std::scoped_lock lock(lock_);
    if (!undo_ || pending_) return;
    pending_ = Pending{ *undo_, nextTicket_++, false, true };
}

void SettingsDraft::ForgetUndo()
{
    std::scoped_lock lock(lock_);
    undo_.reset();
}

SettingsDraft::State SettingsDraft::Read() const
{
    std::scoped_lock lock(lock_);
    return !pending_ ? State::saved : pending_->queued ? State::saving : State::editing;
}

}
