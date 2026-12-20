#pragma once

#include "Settings.h"

#include <cstdint>
#include <mutex>
#include <optional>

namespace SPS::Menu {

// The menu's edits on their way to the game thread.
//
// The menu thread edits a copy. The copy is handed over once the player lets go
// of the control, so a slider drag is one change and one file write instead of
// one per frame. The game thread applies it. Until then the menu keeps showing
// the copy, so values never jump back while the change is queued.
class SettingsDraft {
public:
    enum class State { saved, editing, saving };

    // Menu thread. The value to show: the waiting edit, or the live settings.
    [[nodiscard]] Core::Settings View(const Core::Settings& live) const;
    void Edit(const Core::Settings& value);
    // Ready to hand over: returns the ticket to queue, or nothing while a
    // control is still held or when there is nothing new.
    [[nodiscard]] std::optional<std::uint64_t> TakeReady(bool controlHeld);

    // Game thread. The value for this ticket, or nothing when a newer edit
    // replaced it (that edit has its own ticket).
    [[nodiscard]] std::optional<Core::Settings> Begin(std::uint64_t ticket) const;
    void Finish(std::uint64_t ticket, const Core::Settings& previous);
    // The value turned out to be what is already set.
    void Discard(std::uint64_t ticket);

    // One step back. An undo is not itself undoable.
    [[nodiscard]] bool CanUndo() const;
    void RequestUndo();
    // The settings were replaced from outside (file reload): the old value is
    // no longer the last change.
    void ForgetUndo();

    [[nodiscard]] State Read() const;

private:
    struct Pending {
        Core::Settings value;
        std::uint64_t ticket{ 0 };
        bool queued{ false };
        bool undo{ false };
    };

    mutable std::mutex lock_;
    std::optional<Pending> pending_;
    std::optional<Core::Settings> undo_;
    std::uint64_t nextTicket_{ 1 };
};

}
