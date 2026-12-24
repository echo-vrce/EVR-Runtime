// Party invite fixes of EVR-Runtime 0.10.4 (runtime/src/party/party_pc.cpp InviteShown / VisibleInvite / the popup
// pass in S_Update), as a platform-free helper for party_object.cpp (lane U2, 2026-12-20; a file of its own so the
// party object's other edits do not collide). Header-only: no build line changes.
//
// An invite is hidden from the game until its sender is named (a names-map entry, asked once even when Atlas has no
// name), or kNameWaitMs passed since it was first seen: the game reads a sender's name once, when the invite count
// goes up, and keeps it, so it never shows PLAYER. The game's invite index counts only shown invites (newest first,
// the model's order). The invite popup is raised once per invite, when it becomes shown. Accept takes the invite the
// popup showed (by party id), wherever the model now keeps it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <set>

namespace evr::quest::party {

class InviteGate {
 public:
    static constexpr std::uint64_t kNameWaitMs = 3000;  // party_pc.cpp kInviteNameWaitMs

    /// `inv` has partyId and senderId; `named(senderId)` says whether the names map has the sender.
    template <class Inv, class Named>
    bool Shown(const Inv& inv, const Named& named, std::uint64_t nowMs) {
        if (named(inv.senderId)) return true;
        const std::uint64_t seen = seen_.emplace(inv.partyId, nowMs).first->second;
        return nowMs - seen >= kNameWaitMs;
    }

    /// The shown invites' count (party_pc.cpp S_InviteCount). `model.InviteAt(i)` is null past the end.
    template <class Model, class Named>
    std::uint32_t Count(const Model& model, const Named& named, std::uint64_t nowMs) {
        std::uint32_t n = 0;
        for (std::size_t i = 0; model.InviteAt(i) != nullptr; ++i) n += Shown(*model.InviteAt(i), named, nowMs) ? 1U : 0U;
        return n;
    }

    /// The game's index-th invite among the shown ones, and its index in the model (party_pc.cpp VisibleInvite).
    template <class Model, class Named>
    auto Visible(const Model& model, std::int32_t index, const Named& named, std::uint64_t nowMs,
                 std::size_t* modelIndex = nullptr) -> decltype(model.InviteAt(0)) {
        if (index < 0) return nullptr;
        std::int32_t at = 0;
        for (std::size_t i = 0; model.InviteAt(i) != nullptr; ++i) {
            const auto inv = model.InviteAt(i);
            if (!Shown(*inv, named, nowMs)) continue;
            if (at++ == index) {
                if (modelIndex != nullptr) *modelIndex = i;
                return inv;
            }
        }
        return nullptr;
    }

    /// The model index of the invite with `partyId`, or -1 (accept: the same invite, wherever it now is).
    template <class Model>
    static long IndexOfParty(const Model& model, std::uint64_t partyId) {
        for (std::size_t i = 0; model.InviteAt(i) != nullptr; ++i)
            if (model.InviteAt(i)->partyId == partyId) return static_cast<long>(i);
        return -1;
    }

    /// Once per frame: how many popups are due now (invites shown for the first time); forgets invites that are
    /// gone (party_pc.cpp S_Update, 0.10.4).
    template <class Model, class Named>
    int DuePopups(const Model& model, const Named& named, std::uint64_t nowMs) {
        std::set<std::uint64_t> present;
        int due = 0;
        for (std::size_t i = 0; model.InviteAt(i) != nullptr; ++i) {
            const auto inv = model.InviteAt(i);
            present.insert(inv->partyId);
            if (Shown(*inv, named, nowMs) && popped_.insert(inv->partyId).second) ++due;
        }
        for (auto it = popped_.begin(); it != popped_.end();) it = present.count(*it) ? std::next(it) : popped_.erase(it);
        for (auto it = seen_.begin(); it != seen_.end();) it = present.count(it->first) ? std::next(it) : seen_.erase(it);
        return due;
    }

    /// No popup for this party's invite: the player asked for it.
    void Popped(std::uint64_t partyId) { popped_.insert(partyId); }

    /// The popups went away without an answer (a level loaded): they are raised again.
    void PopupsLost() { popped_.clear(); }

 private:
    std::map<std::uint64_t, std::uint64_t> seen_;  // party id -> first seen (ms)
    std::set<std::uint64_t> popped_;               // party ids whose popup was raised
};

}  // namespace evr::quest::party
