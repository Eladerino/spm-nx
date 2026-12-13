#pragma once

// The choice half of the quick character / Pixl cycles (spm_map_sweep.cpp
// CycleCharacter / CyclePixl), kept free of guest memory so a host test can
// cover it (switch/tests/quick_cycle_test.cpp). A pouch character or Pixl
// slot is four bytes in the game: selectable, selected, then the item id as
// an s16 (pouchMakeCharSelectable / pouchMakePixlSelectable write the first
// byte, pouchGetCurPixl reads the second). Only the two fields the choice
// needs are carried here.
namespace SpmQuickCycle {

struct PouchSlot {
    bool selectable = false;
    int id = 0;
};

// Tippi is the game's guide, not a pouch Pixl: she is never in the game's
// Pixl menu, and an item 220 left in a slot by an older cheat menu crashed
// when selected there (see SetTippi in spm_map_sweep.cpp).
inline constexpr int kTippiId = 220;

inline bool PixlEligible(const PouchSlot& slot) {
    return slot.selectable && slot.id != 0 && slot.id != kTippiId;
}

// The radial's revalidation at confirm time: the chosen Pixl is still in a
// selectable slot (the world may have moved on while the menu was up).
inline bool PixlSelectable(const PouchSlot* slots, int count, int id) {
    if (slots == nullptr || id == 0 || id == kTippiId) return false;
    for (int i = 0; i < count; ++i)
        if (PixlEligible(slots[i]) && slots[i].id == id) return true;
    return false;
}

// The same test for a character index: its own slot, holding its own item,
// selectable.
inline bool CharacterSelectable(const PouchSlot* slots, int count, int index) {
    return slots != nullptr && index >= 0 && index < count && slots[index].selectable &&
           slots[index].id == 216 + index;
}

// The next Pixl to cycle to, in pouch slot order after the one in use,
// wrapping. 0 when there is nowhere to go: fewer than two distinct eligible
// Pixls, or the only eligible one is already in use. A current id that is in
// no slot (none in use, or a slot a cheat emptied) starts the walk at the
// first slot. Duplicate ids in slots count once and are never cycled to
// from themselves.
inline int NextPixlId(const PouchSlot* slots, int count, int current) {
    if (slots == nullptr || count <= 0) return 0;
    int distinct = 0;
    for (int i = 0; i < count; ++i) {
        if (!PixlEligible(slots[i])) continue;
        bool seen = false;
        for (int j = 0; j < i; ++j) seen = seen || (PixlEligible(slots[j]) && slots[j].id == slots[i].id);
        if (!seen) ++distinct;
    }
    if (distinct < 2) return 0;
    int start = 0;
    for (int i = 0; i < count; ++i) {
        if (slots[i].id == current && current != 0) {
            start = i + 1;
            break;
        }
    }
    for (int step = 0; step < count; ++step) {
        const PouchSlot& slot = slots[(start + step) % count];
        if (PixlEligible(slot) && slot.id != current) return slot.id;
    }
    return 0;
}

// The next character index (0 Mario .. 3 Luigi) after the one in play: the
// slot must hold that character's item (216 + index) and be selectable, the
// same test the game's character menu applies. -1 when no other character
// qualifies, or the current index is not a character at all.
inline int NextCharacterIndex(const PouchSlot* slots, int count, int current) {
    if (slots == nullptr || count <= 0 || current < 0 || current >= count) return -1;
    for (int step = 1; step < count; ++step) {
        const int next = (current + step) % count;
        if (CharacterSelectable(slots, count, next)) return next;
    }
    return -1;
}

}  // namespace SpmQuickCycle
