#pragma once
#include <cstdint>

namespace theme {
inline constexpr uint32_t Bg          = 0x121316;  // deep matte obsidian
inline constexpr uint32_t Surface     = 0x18191C;  // cards, dock
inline constexpr uint32_t SurfaceHi   = 0x1E2024;  // hovered surface
inline constexpr uint32_t Keycap      = 0x222429;
inline constexpr uint32_t KeycapEdge  = 0x2C2F36;
inline constexpr uint32_t Border      = 0x22242A;  // 1px hairlines
inline constexpr uint32_t Text        = 0xECEDEF;
inline constexpr uint32_t TextDim     = 0xA3A6AE;
inline constexpr uint32_t TextMuted   = 0x6E727B;
inline constexpr uint32_t Accent      = 0xFF7A59;  // warm coral (logo)
inline constexpr uint32_t AccentHi    = 0xFF9A76;  // coral highlight (logo gradient top)
inline constexpr uint32_t Obsidian    = 0x14161B;  // logo badge fill
inline constexpr uint32_t IconFg      = 0xE2E4E9;  // default icon stroke (cool silver)
inline constexpr uint32_t IconDim     = 0x8A8F9D;  // secondary / decorative icons
inline constexpr uint32_t Mint        = 0x10B981;  // primary confirmation
inline constexpr uint32_t Tint        = 0x0B0D12;  // overlay dim
inline constexpr uint32_t SwitchOff   = 0x2E3138;
inline constexpr uint32_t CloseHover  = 0xC42B1C;
inline constexpr float    TintAlpha   = 0.45f;
}
