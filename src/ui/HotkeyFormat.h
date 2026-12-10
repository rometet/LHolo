// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi
//
// Pure hotkey formatting helpers. These functions do not read session state;
// callers pass the key and modifier mask explicitly.

#pragma once

#include "input/HotkeyTypes.h"

#include <string>

namespace lholo::ui {

inline constexpr unsigned int kHotkeyModifierControl = 1u;
inline constexpr unsigned int kHotkeyModifierAlt     = 2u;
inline constexpr unsigned int kHotkeyModifierShift   = 4u;

bool isModifierKey(unsigned int key);

// Human-readable key name from the active keyboard layout. Never returns a raw
// VK number: an unmappable key falls back to a localized "unknown key" label.
std::string hotkeyName(unsigned int key);

// "Ctrl + Alt" style prefix for a modifier mask. Returns an empty string for a
// zero mask. Uses the same modifier order as hotkeyChordName.
std::string modifierChordName(unsigned int modifiers);

std::string hotkeyChordName(unsigned int modifiers, unsigned int key);

} // namespace lholo::ui
